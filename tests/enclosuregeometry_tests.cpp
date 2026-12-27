// Tests for the enclosure diagram's geometry (enclosuregeometry.h) and the
// port-length maths it shares with the Port tab (portgeometry.h).
#include "enclosuregeometry.h"
#include <cstdio>
#include <cmath>

static int g_failures = 0;
static void check(bool cond, const char *msg) {
    if (!cond) { std::printf("FAIL: %s\n", msg); ++g_failures; }
    else       { std::printf("ok:   %s\n", msg); }
}

static BoxModel driver()
{
    BoxModel m;
    m.fs = 41.6; m.Qms = 5.46; m.Qes = 0.37; m.Qts = 0.35;
    m.Re = 3.6;  m.mms_g = 56.2; m.BL = 11.96; m.Sd_cm2 = 208.7; m.Vas_L = 15.9;
    m.numDrivers = 1;
    return m;
}
static BoxModel vented()
{
    BoxModel m = driver();
    m.encType = BoxModel::EncType::Vented;
    m.volumeL = 25.0; m.fb = 38.0; m.QL = 7.0;
    m.portShape = 0; m.portWidth_mm = 68.0; m.numPorts = 1;
    return m;
}

int main()
{
    using namespace encgeo;
    using Status = PortFit::Status;

    // ── Port length: the values the Port tab shows ────────────────
    // (read off the app for these inputs before the maths was shared)
    {
        BoxModel a = vented(); a.portInsertDepth_mm = 30.0;
        const auto la = portgeo::portLength(portgeo::mainPort(a));
        std::printf("      25 L / 38 Hz / Ø68, 30 mm inserted: %.1f mm\n", la.physical_m * 1000.0);
        check(std::fabs(la.physical_m * 1000.0 - 251.0) < 0.6, "round port: 251 mm, as the Port tab shows");

        BoxModel b = vented();
        b.volumeL = 50.0; b.portShape = 1; b.portWidth_mm = 150.0; b.portHeight_mm = 40.0;
        b.numPorts = 2; b.portWalls = 0;
        const auto lb = portgeo::portLength(portgeo::mainPort(b));
        std::printf("      50 L / 38 Hz / 2 x 150x40: %.1f mm\n", lb.physical_m * 1000.0);
        check(std::fabs(lb.physical_m * 1000.0 - 434.0) < 0.6, "two slot ports: 434 mm each, as the Port tab shows");

        // BP4: the main controls describe the FRONT chamber's port.
        BoxModel c = driver();
        c.encType = BoxModel::EncType::Bandpass4;
        c.volumeL = 10.0; c.volumeFront_L = 12.0; c.fbFront = 65.0;
        c.portShape = 0; c.portWidth_mm = 75.0; c.numPorts = 1;
        const auto pc = portgeo::mainPort(c);
        const auto lc = portgeo::portLength(pc);
        std::printf("      BP4 front 12 L / 65 Hz / Ø75: %.1f mm\n", lc.physical_m * 1000.0);
        check(pc.volume_m3 == 0.012 && pc.fb == 65.0, "BP4: main port tunes the front chamber");
        check(std::fabs(lc.physical_m * 1000.0 - 206.0) < 0.6, "BP4 front port: 206 mm, as the Port tab shows");

        check(std::fabs(la.effective_m - (la.physical_m + la.endCorrection_m)) < 1e-12,
              "effective length = physical + end correction");
        // Open at both ends: the first pipe resonance is half a wavelength long.
        check(std::abs(portgeo::pipeResonance(la, 1) * 2.0 * la.effective_m / pp::g_C - 1.0) < 1e-12
              && std::abs(portgeo::pipeResonance(la, 2) / portgeo::pipeResonance(la, 1) - 2.0) < 1e-12
              && portgeo::pipeResonance({}, 1) == 0.0,
              "pipe resonances: c/2L, then twice that; none without a port");

        check(!portgeo::mainPort(driver()).valid && !portgeo::frontPort(vented()).valid,
              "no port spec for enclosure types without that port");

        // Inserting the tube raises the end correction, so the tube gets shorter.
        BoxModel free = vented(), full = vented();
        full.portInsertDepth_mm = 1000.0;
        check(portgeo::portLength(portgeo::mainPort(full)).physical_m
              < portgeo::portLength(portgeo::mainPort(free)).physical_m,
              "a fully inserted round port needs less length");
        // More shared walls likewise for a slot port.
        BoxModel w0 = b, w3 = b; w3.portWalls = 3;
        check(portgeo::portLength(portgeo::mainPort(w3)).physical_m
              < portgeo::portLength(portgeo::mainPort(w0)).physical_m,
              "a slot port sharing walls needs less length");
        // A port too small for the tuning: its end correction alone is already
        // more air mass than the tuning allows, so no length is left.
        BoxModel tiny = vented(); tiny.portWidth_mm = 20.0; tiny.fb = 80.0; tiny.volumeL = 200.0;
        check(portgeo::portLength(portgeo::mainPort(tiny)).physical_m <= 0.0,
              "undersized port: no positive length");
        const Layout lt0 = layoutFor(tiny);
        check(lt0.port.present && lt0.port.length_m == 0.0 && lt0.warnings.size() == 1
              && lt0.warnings[0].contains("too small"), "undersized port is flagged, not drawn with a length");
    }

    // ── Assumed box ───────────────────────────────────────────────
    {
        const BoxDims b = boxFromVolume(0.025);
        std::printf("      25 L box: %.0f x %.0f x %.0f mm\n", b.w * 1e3, b.h * 1e3, b.d * 1e3);
        check(std::fabs(b.w * b.h * b.d - 0.025) < 1e-12, "box: dimensions multiply back to the volume");
        check(std::fabs(b.h / b.w - kPropH / kPropW) < 1e-12
              && std::fabs(b.d / b.w - kPropD / kPropW) < 1e-12, "box: assumed proportions");
        const BoxDims b8 = boxFromVolume(0.2);
        check(std::fabs(b8.d / b.d - 2.0) < 1e-9, "box: 8x the volume is 2x each side");
        check(boxFromVolume(0.0).w == 0.0 && boxFromVolume(-1.0).w == 0.0, "box: no volume, no box");

        // A baffle too small for what it carries is enlarged; the volume stays.
        const BoxDims same = boxFor(0.025, 0.10, 0.10);
        // (Within rounding: compilers may fold one of the two cube roots.)
        check(!same.fitted && std::fabs(same.w - b.w) < 1e-12 && std::fabs(same.h - b.h) < 1e-12
              && std::fabs(same.d - b.d) < 1e-12,
              "box: the assumed proportions stand when the baffle is big enough");
        const BoxDims wide = boxFor(0.025, 0.30, 0.10);
        std::printf("      25 L, baffle >= 300 wide: %.0f x %.0f x %.0f mm\n", wide.w * 1e3, wide.h * 1e3, wide.d * 1e3);
        check(wide.fitted && wide.w == 0.30 && std::fabs(wide.w * wide.h * wide.d - 0.025) < 1e-12,
              "box: widened to the width asked for, volume kept");
        check(std::fabs(wide.h / wide.d - kPropH / kPropD) < 1e-9,
              "box: height and depth keep their ratio when only the width grows");
        const BoxDims tall = boxFor(0.025, 0.30, 0.45);
        check(tall.fitted && tall.w == 0.30 && tall.h == 0.45
              && std::fabs(tall.w * tall.h * tall.d - 0.025) < 1e-12 && tall.d < wide.d,
              "box: heightened too when needed; the depth is what is left");
        check(boxFor(0.0, 0.3, 0.3).w == 0.0, "box: no volume, no box");

        const DriverDims d = driverFromSd(208.7);
        check(std::fabs(pp::PI * d.cone_m * d.cone_m / 4.0 - 208.7e-4) < 1e-12,
              "driver: cone diameter reproduces Sd");
        check(d.frame_m > d.cone_m && d.depth_m > 0.0 && d.depth_m < d.frame_m, "driver: frame and depth plausible");
        check(driverFromSd(0.0).frame_m == 0.0, "driver: no Sd, no driver");
    }

    // ── Port fit ──────────────────────────────────────────────────
    {
        check(portFit(0.10, 0.068, 0.30).status == Status::Ok, "fit: 200 mm clear of a 68 mm port is fine");
        const PortFit tight = portFit(0.25, 0.068, 0.30);
        check(tight.status == Status::Tight && std::fabs(tight.clearance_m - 0.05) < 1e-12
              && tight.minClearance_m == 0.068, "fit: 50 mm clear is under one diameter");
        check(portFit(0.231, 0.068, 0.30).status == Status::Ok
              && portFit(0.233, 0.068, 0.30).status == Status::Tight, "fit: the limit is one port diameter");
        check(portFit(0.30, 0.068, 0.30).status == Status::TooLong
              && portFit(0.45, 0.068, 0.30).status == Status::TooLong, "fit: at or past the wall is too long");
        check(portFit(0.0, 0.068, 0.30).status == Status::Ok, "fit: nothing inside the box always fits");
        check(portFit(0.1, 0.068, 0.0).status == Status::None, "fit: unknown depth is not judged");
    }

    // ── Layout per enclosure type ─────────────────────────────────
    {
        // Sealed: a box and a driver, no port.
        BoxModel s = driver(); s.encType = BoxModel::EncType::Sealed; s.volumeL = 12.0;
        const Layout ls = layoutFor(s);
        check(ls.valid && !ls.port.present && ls.warnings.isEmpty() && ls.volume_L == 12.0,
              "sealed: box, no port, no warnings");
        check(ls.sizeNote().contains("assumed"), "size note says the shape is assumed");
        // 12 L in the plain proportions would be 179 mm wide: too narrow for a 199 mm frame.
        std::printf("      sealed 12 L: %.0f x %.0f x %.0f mm, frame %.0f mm\n",
                    ls.box.w * 1e3, ls.box.h * 1e3, ls.box.d * 1e3, ls.driver.frame_m * 1e3);
        check(ls.box.fitted && ls.box.w >= ls.driver.frame_m + 2.0 * kMargin_m - 1e-12
              && ls.box.h >= ls.driver.frame_m + 2.0 * kMargin_m - 1e-12
              && std::fabs(ls.box.w * ls.box.h * ls.box.d - 0.012) < 1e-12,
              "sealed: the box is sized to take the driver, volume kept");
        BoxModel big = s; big.volumeL = 200.0;
        const Layout lbig = layoutFor(big);
        check(!lbig.box.fitted && lbig.sizeNote().contains("assumed proportions"),
              "a roomy box keeps the plain proportions");
        // Two drivers need twice the baffle width.
        BoxModel two = s; two.numDrivers = 2; two.volumeL = 24.0;
        check(layoutFor(two).box.w >= 2.0 * ls.driver.frame_m + 3.0 * kMargin_m - 1e-12,
              "two drivers: the baffle takes both side by side");
        // A driver in far too little volume: even the smallest baffle leaves no depth.
        BoxModel cramped = s; cramped.volumeL = 5.0;
        const Layout lc = layoutFor(cramped);
        std::printf("      sealed 5 L: depth %.0f mm, driver needs %.0f mm\n",
                    lc.box.d * 1e3, lc.driver.depth_m * 1e3);
        check(lc.warnings.size() == 1 && lc.warnings[0].contains("behind the baffle")
              && lc.warnings[0].contains("this box"), "a box too shallow for the driver is flagged");

        // Vented, round tube standing outside by default.
        const Layout lv = layoutFor(vented());
        check(lv.port.present && lv.port.name == "Port" && lv.port.inside_m == 0.0
              && std::fabs(lv.port.outside_m - lv.port.length_m) < 1e-12,
              "vented round port: stands outside until it is inserted");
        check(lv.port.fit.status == Status::Ok && lv.warnings.isEmpty(), "port outside the box: nothing to warn about");
        check(lv.port.sizeText().startsWith(QString::fromUtf8("Ø 68 × ")) && lv.port.sizeText().endsWith(" mm"),
              "port label: bore and length");
        check(lv.box.h >= lv.driver.frame_m + 2.0 * kMargin_m + portBand_m(lv.port.spec) - 1e-12,
              "vented: the baffle is tall enough for the driver above the port");
        check(std::fabs(portBand_m(lv.port.spec) - (0.068 + 2 * 0.003 + kMargin_m)) < 1e-12,
              "port band: bore, both tube walls and the gap under it");

        // Inserted most of the way: its end comes too close to the back wall.
        BoxModel in = vented(); in.portInsertDepth_mm = 250.0;
        const Layout li = layoutFor(in);
        std::printf("      inserted 250 mm in a %.0f mm deep box: clearance %.0f mm\n",
                    li.box.d * 1e3, li.port.fit.clearance_m * 1e3);
        check(li.port.fit.status == Status::Tight && li.warnings.size() == 1
              && li.warnings[0].contains("one port diameter"), "inserted port near the back wall is flagged");
        check(std::fabs(li.port.inside_m + li.port.outside_m - li.port.length_m) < 1e-12,
              "inside + outside = port length");

        // A slot port is built inside; a long one does not fit the depth.
        BoxModel slot = vented();
        slot.portShape = 1; slot.portWidth_mm = 150.0; slot.portHeight_mm = 40.0; slot.numPorts = 2;
        const Layout lsl = layoutFor(slot);
        check(lsl.port.inside_m == lsl.port.length_m && lsl.port.outside_m == 0.0
              && lsl.port.bore_m == 0.040, "slot port: all inside, shows its height in section");
        check(lsl.port.fit.status == Status::TooLong && lsl.warnings.size() == 1
              && lsl.warnings[0].contains("bend"), "slot port longer than the box is deep is flagged");
        check(lsl.port.sizeText().startsWith(QString::fromUtf8("2 × 150 × 40 × ")), "several ports: count first");
        check(lsl.box.w >= 2 * 0.150 + 3 * kMargin_m - 1e-12, "slot ports: the baffle takes them side by side");
        // Sharing enclosure walls puts the slot on the floor: one board less.
        BoxModel shared = slot; shared.portWalls = 2;
        const auto ss = portgeo::mainPort(shared), sf = portgeo::mainPort(slot);
        check(portOnFloor(ss) && !portOnFloor(sf)
              && std::fabs(portBand_m(sf) - portBand_m(ss) - (kPanel_m + kMargin_m)) < 1e-12,
              "slot port on shared walls sits on the floor");

        // Bandpass: depth split by volume, ports checked against their own chamber.
        BoxModel bp = driver();
        bp.encType = BoxModel::EncType::Bandpass6;
        bp.volumeL = 10.0; bp.fb = 35.0; bp.volumeFront_L = 30.0; bp.fbFront = 65.0;
        bp.portWidth_mm = 60.0; bp.portFrontWidth_mm = 75.0;
        const Layout lb = layoutFor(bp);
        check(lb.valid && std::fabs(lb.rearDepth_m / lb.frontDepth_m - 10.0 / 30.0) < 1e-9
              && std::fabs(lb.rearDepth_m + lb.frontDepth_m - lb.box.d) < 1e-12,
              "bandpass: chambers share the depth in proportion to their volumes");
        check(std::fabs(lb.box.w * lb.box.h * lb.box.d - 0.040) < 1e-12, "bandpass: box holds both chambers");
        check(lb.port.name == "Rear port" && lb.frontPort.name == "Front port"
              && lb.frontPort.spec.volume_m3 == 0.030, "BP6: rear and front ports, each on its chamber");
        bp.encType = BoxModel::EncType::Bandpass4;
        const Layout l4 = layoutFor(bp);
        check(l4.port.present && l4.port.name == "Port" && !l4.frontPort.present
              && l4.port.spec.fb == 65.0, "BP4: one port, on the front chamber");
        // The motor stands in the rear chamber: a thin one is flagged.
        BoxModel thin = bp; thin.volumeL = 2.0; thin.volumeFront_L = 30.0;
        const Layout lth = layoutFor(thin);
        bool rearFlag = false;
        for (const QString &w : lth.warnings) rearFlag = rearFlag || w.contains("the rear chamber");
        std::printf("      BP4 rear 2 L: rear depth %.0f mm, driver needs %.0f mm\n",
                    lth.rearDepth_m * 1e3, lth.driver.depth_m * 1e3);
        check(rearFlag, "bandpass: a rear chamber too shallow for the motor is flagged");

        // Infinite baffle: a driver in a wall.
        BoxModel ib = driver(); ib.encType = BoxModel::EncType::IB;
        const Layout lib = layoutFor(ib);
        check(lib.valid && lib.box.w == 0.0 && lib.sizeNote().isEmpty(), "infinite baffle: no box");

        // Stuffing travels with the chamber it is in.
        {
            BoxModel s = driver();
            s.encType = BoxModel::EncType::Sealed; s.volumeL = 20.0; s.stuffing_kgm3 = 12.0;
            s.stuffingFront_kgm3 = 5.0;                           // not a bandpass: ignored
            const Layout ls = layoutFor(s);
            check(ls.stuffing_kgm3 == 12.0 && ls.frontStuffing_kgm3 == 0.0, "sealed: stuffing in the box");
            s.encType = BoxModel::EncType::Bandpass4; s.volumeFront_L = 15.0; s.fbFront = 60.0;
            const Layout lb4 = layoutFor(s);
            check(lb4.stuffing_kgm3 == 12.0 && lb4.frontStuffing_kgm3 == 5.0,
                  "bandpass: rear and front stuffing kept apart");
            s.encType = BoxModel::EncType::IB;
            check(layoutFor(s).stuffing_kgm3 == 0.0, "infinite baffle: none");
        }

        // Transmission line.
        BoxModel tl = driver();
        tl.encType = BoxModel::EncType::TransmissionLine;
        tl.lineLength_cm = 160.0; tl.lineShape = 1; tl.lineWidth_mm = 180.0; tl.lineHeight_mm = 100.0;
        tl.lineMouthWidth_mm = 90.0; tl.lineMouthHeight_mm = 100.0;
        tl.lineDriverOffset_pct = 25.0; tl.lineStuffing_kgm3 = 6.0;
        const Layout lt = layoutFor(tl);
        check(lt.valid && lt.lineLength_m == 1.6 && std::fabs(lt.driverPos_m - 0.4) < 1e-12,
              "line: length and driver position");
        check(lt.lineMouth_m < lt.lineThroat_m
              && std::fabs(lt.lineThroat_m - 2.0 * std::sqrt(0.18 * 0.10 / pp::PI)) < 1e-12,
              "line: a taper in width still shows, as equal-area heights");
        tl.lineDualDriver = 1; tl.lineClosedEnd = 1; tl.lineDualFlip = 1; tl.lineDriver2Offset_pct = 10.0;
        const Layout ld = layoutFor(tl);
        check(ld.lineDual && ld.lineClosed && ld.lineFlip && std::fabs(ld.driver2Pos_m - 0.16) < 1e-12,
              "line: second driver, measured from its own end");

        // Drivers.
        BoxModel iso = vented(); iso.mounting = BoxModel::Mounting::Isobaric; iso.numDrivers = 2;
        const Layout lis = layoutFor(iso);
        check(lis.isobaric && lis.drivers == 2, "isobaric pairs are reported as such");
    }

    // ── Entered inside dimensions replace the assumed shape ───────
    // Any of width / height / depth may be given (0 = left to TSBoss). What is
    // not given is worked out from the volume, so the box still holds it; all
    // three given are drawn exactly as entered, whatever volume they enclose.
    {
        const double V = 0.025;
        auto vol = [](const BoxDims &b) { return b.w * b.h * b.d; };

        const BoxDims all = boxFor(V, 0.0, 0.0, { 0.300, 0.400, 0.250 });
        check(all.w == 0.300 && all.h == 0.400 && all.d == 0.250 && all.given() == 3 && !all.fitted,
              "entered: all three dimensions are used exactly");

        const BoxDims wh = boxFor(V, 0.0, 0.0, { 0.300, 0.400, 0.0 });
        check(wh.w == 0.300 && wh.h == 0.400 && std::fabs(vol(wh) - V) < 1e-12 && wh.given() == 2
              && wh.wGiven && wh.hGiven && !wh.dGiven, "entered W and H: depth is what the volume leaves");
        const BoxDims wd = boxFor(V, 0.0, 0.0, { 0.300, 0.0, 0.250 });
        check(wd.w == 0.300 && wd.d == 0.250 && std::fabs(vol(wd) - V) < 1e-12,
              "entered W and D: height is what the volume leaves");
        const BoxDims hd = boxFor(V, 0.0, 0.0, { 0.0, 0.400, 0.250 });
        check(hd.h == 0.400 && hd.d == 0.250 && std::fabs(vol(hd) - V) < 1e-12,
              "entered H and D: width is what the volume leaves");

        // One given: the other two keep their usual ratio to each other.
        const BoxDims w1 = boxFor(V, 0.0, 0.0, { 0.300, 0.0, 0.0 });
        check(w1.w == 0.300 && std::fabs(vol(w1) - V) < 1e-12
              && std::fabs(w1.h / w1.d - kPropH / kPropD) < 1e-12, "entered W: height and depth share the rest");
        const BoxDims h1 = boxFor(V, 0.0, 0.0, { 0.0, 0.400, 0.0 });
        check(h1.h == 0.400 && std::fabs(vol(h1) - V) < 1e-12
              && std::fabs(h1.w / h1.d - kPropW / kPropD) < 1e-12, "entered H: width and depth share the rest");
        const BoxDims d1 = boxFor(V, 0.0, 0.0, { 0.0, 0.0, 0.200 });
        check(d1.d == 0.200 && std::fabs(vol(d1) - V) < 1e-12
              && std::fabs(d1.w / d1.h - kPropW / kPropH) < 1e-12, "entered D: width and height share the rest");

        // The free dimensions still make room for what the baffle carries...
        const BoxDims d2 = boxFor(V, 0.40, 0.25, { 0.0, 0.0, 0.200 });
        check(d2.d == 0.200 && d2.w >= 0.40 - 1e-12 && d2.h >= 0.25 - 1e-12 && std::fabs(vol(d2) - V) < 1e-12,
              "entered D: the baffle is reshaped to take the driver");
        const BoxDims w2 = boxFor(V, 0.0, 0.45, { 0.300, 0.0, 0.0 });
        check(w2.w == 0.300 && w2.h == 0.45 && std::fabs(vol(w2) - V) < 1e-12,
              "entered W: height is raised to what the baffle needs");
        // ...but an entered dimension is never changed to do it.
        const BoxDims w3 = boxFor(V, 0.50, 0.0, { 0.300, 0.0, 0.0 });
        check(w3.w == 0.300, "entered W: kept even when the baffle needs more");
        check(boxFor(V, 0.0, 0.0, {}).given() == 0
              && std::fabs(boxFor(V, 0.0, 0.0, {}).w - boxFromVolume(V).w) < 1e-12,
              "nothing entered: the assumed proportions, as before");
    }
    {
        auto has = [](const QStringList &l, const char *needle) {
            for (const QString &s : l) if (s.contains(needle)) return true;
            return false;
        };
        // 25 L vented, built 300 x 400 x 250 inside (30 L gross).
        BoxModel m = vented();
        m.boxWidth_mm = 300.0; m.boxHeight_mm = 400.0; m.boxDepth_mm = 250.0;
        const Layout l = layoutFor(m);
        check(l.valid && l.box.w == 0.300 && l.box.h == 0.400 && l.box.d == 0.250,
              "layout: the box is drawn with the entered dimensions");
        std::printf("      note: %s\n", l.sizeNote().toUtf8().constData());
        check(l.sizeNote().contains("as entered") && !l.sizeNote().contains("assumed")
              && l.sizeNote().startsWith("300"), "layout: the note says the size is as entered");
        for (const QString &f : l.facts) std::printf("      fact: %s\n", f.toUtf8().constData());
        check(has(l.facts, "30.0 L") && has(l.facts, "25.0 L") && !l.hasWarning(),
              "layout: a larger gross volume is noted, not flagged");
        check(layoutFor(vented()).facts.isEmpty() && layoutFor(vented()).sizeNote().contains("assumed"),
              "layout: nothing entered, nothing noted");

        // Dimensions that cannot hold the model's volume are a real conflict.
        BoxModel small = m; small.boxDepth_mm = 150.0;                // 18 L for a 25 L model
        const Layout ls = layoutFor(small);
        check(has(ls.warnings, "18.0 L") && has(ls.warnings, "less than"),
              "layout: dimensions smaller than the volume are flagged");
        BoxModel exact = m; exact.boxDepth_mm = 25.0e6 / (300.0 * 400.0);   // 208.33 mm: exactly 25 L
        check(layoutFor(exact).facts.isEmpty() && !layoutFor(exact).hasWarning(),
              "layout: dimensions that match the volume need no remark");

        // The port is checked against the entered depth, stated without 'about'.
        BoxModel deepPort = m; deepPort.portInsertDepth_mm = 240.0;   // 251 mm tube, 240 mm inside
        const Layout lp = layoutFor(deepPort);
        check(lp.port.fit.status == Status::Tight && std::fabs(lp.port.fit.clearance_m - 0.010) < 1e-9,
              "layout: port clearance is measured against the entered depth");
        BoxModel shallow = deepPort; shallow.boxDepth_mm = 200.0; shallow.boxHeight_mm = 500.0;
        const Layout lq = layoutFor(shallow);
        check(lq.port.fit.status == Status::TooLong && has(lq.warnings, "a chamber 200 mm deep")
              && !has(lq.warnings, "about 200"), "layout: a port too long for the entered depth, said exactly");

        // A baffle the driver cannot go on (frame about 199 mm).
        BoxModel narrow = m; narrow.boxWidth_mm = 150.0;
        const Layout ln = layoutFor(narrow);
        for (const QString &w : ln.warnings) std::printf("      warn: %s\n", w.toUtf8().constData());
        check(has(ln.warnings, "150 mm wide") && ln.box.w == 0.150,
              "layout: a baffle too narrow for the driver is flagged, not widened");
        // Too low to put the port under the driver, but wide enough to put it
        // beside it (a car-sub box): that is a layout, not a fault.
        BoxModel low = m; low.boxHeight_mm = 200.0; low.boxDepth_mm = 450.0;      // 300 x 200 x 450
        const Layout ll = layoutFor(low);
        for (const QString &f : ll.facts) std::printf("      fact: %s\n", f.toUtf8().constData());
        check(ll.portBeside && has(ll.facts, "beside") && !ll.hasWarning(),
              "layout: a low, wide baffle takes the port beside the driver");
        check(!l.portBeside && !layoutFor(vented()).portBeside, "layout: otherwise the port is under the driver");
        BoxModel cramped = low; cramped.boxWidth_mm = 250.0; cramped.boxDepth_mm = 600.0;   // 250 x 200 x 600
        const Layout lc = layoutFor(cramped);
        for (const QString &w : lc.warnings) std::printf("      warn: %s\n", w.toUtf8().constData());
        check(!lc.portBeside && has(lc.warnings, "250 × 200 mm") && has(lc.warnings, "neither above"),
              "layout: a baffle too small either way is flagged");
        BoxModel flat = m; flat.boxHeight_mm = 150.0; flat.boxWidth_mm = 600.0; flat.boxDepth_mm = 400.0;
        check(has(layoutFor(flat).warnings, "150 mm high inside; the driver's frame"),
              "layout: a box lower than the driver's frame is flagged");
        // Bandpass ports leave through the end walls and are checked there.
        BoxModel bpLow = driver();
        bpLow.encType = BoxModel::EncType::Bandpass4;
        bpLow.volumeL = 10.0; bpLow.volumeFront_L = 15.0; bpLow.fbFront = 65.0;
        bpLow.portShape = 1; bpLow.portWidth_mm = 320.0; bpLow.portHeight_mm = 40.0; bpLow.numPorts = 1;
        bpLow.boxWidth_mm = 300.0; bpLow.boxHeight_mm = 300.0; bpLow.boxDepth_mm = 300.0;
        check(has(layoutFor(bpLow).warnings, "300 mm wide inside; port takes 320 mm"),
              "bandpass: a port wider than the entered box is flagged");
        BoxModel thin = m; thin.boxDepth_mm = 80.0; thin.boxWidth_mm = 500.0; thin.boxHeight_mm = 700.0;
        check(has(layoutFor(thin).warnings, "this box is only 80 mm deep"),
              "layout: a box too shallow for the driver, said exactly");

        // One dimension: the rest follows from the volume and says so.
        BoxModel onlyD = vented(); onlyD.boxDepth_mm = 200.0;
        const Layout lo = layoutFor(onlyD);
        std::printf("      note: %s\n", lo.sizeNote().toUtf8().constData());
        check(lo.box.d == 0.200 && std::fabs(lo.box.w * lo.box.h * lo.box.d - 0.025) < 1e-12
              && lo.sizeNote().contains("depth as entered") && lo.facts.isEmpty(),
              "layout: depth entered, width and height from the volume");

        // Bandpass: the dimensions are the whole box; the divider follows the volumes.
        BoxModel bp = driver();
        bp.encType = BoxModel::EncType::Bandpass4;
        bp.volumeL = 10.0; bp.volumeFront_L = 15.0; bp.fbFront = 65.0;
        bp.portShape = 0; bp.portWidth_mm = 75.0; bp.numPorts = 1;
        bp.boxWidth_mm = 300.0; bp.boxHeight_mm = 300.0; bp.boxDepth_mm = 300.0;      // 27 L for 25 L
        const Layout lb = layoutFor(bp);
        check(lb.box.w == 0.300 && lb.box.h == 0.300
              && std::fabs(lb.rearDepth_m - 0.120) < 1e-12 && std::fabs(lb.frontDepth_m - 0.180) < 1e-12,
              "bandpass: entered box, depth divided by chamber volume");
        check(has(lb.facts, "27.0 L") && has(lb.facts, "25.0 L"), "bandpass: gross volume against both chambers");

        // Types without a box ignore the fields.
        BoxModel ib = driver(); ib.encType = BoxModel::EncType::IB; ib.boxWidth_mm = 300.0;
        check(layoutFor(ib).box.w == 0.0, "infinite baffle: entered dimensions are ignored");
    }

    // ── An 8-inch woofer in 5.16 L: where the findings used to mislead ──
    {
        auto has = [](const QStringList &l, const char *text) {
            for (const QString &t : l) if (t.contains(QLatin1String(text))) return true;
            return false;
        };
        BoxModel m;
        m.Sd_cm2 = 208.7; m.volumeL = 5.16;
        const Layout ls = layoutFor(m);
        std::printf("      driver %.0f mm deep, box %.0f mm deep\n",
                    ls.driver.depth_m * 1000.0, ls.box.d * 1000.0);
        check(ls.box.d >= ls.driver.depth_m && ls.warnings.isEmpty() && has(ls.facts, "Tight behind the driver"),
              "a driver that just fits is a remark, not \"too shallow\"");

        m.encType = BoxModel::EncType::Vented;
        m.fb = 35.0; m.portShape = 0; m.portWidth_mm = 75.0; m.numPorts = 1;
        m.boxHeight_mm = 200.0; m.boxDepth_mm = 110.0;
        const Layout lv = layoutFor(m);
        check(lv.port.clash && has(lv.warnings, "fit neither above nor beside"),
              "port and driver on the same part of the baffle: marked as a clash");
        check(has(lv.warnings, "9 times the size of the box"), "a 2 m port on a 5 L box is called out");

        m.volumeL = 14.0; m.fb = 38.0; m.boxHeight_mm = 0.0; m.boxDepth_mm = 0.0;
        const Layout lo = layoutFor(m);
        check(!lo.port.clash && lo.warnings.isEmpty(), "14 L at 38 Hz: long port, nothing to complain about");
    }

    if (g_failures) std::printf("\n%d FAILURE(S)\n", g_failures);
    else            std::printf("\nAll enclosuregeometry tests passed.\n");
    return g_failures;
}
